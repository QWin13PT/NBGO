"""Cloud recon (atmosphere stage 5, C0): Fox's cloud draws, what feeds their textures, cloud shadows.

Usage (close other qrenderdoc first; one capture at a time, ~3 min each):
  set MGSVCS_RDC=captures\\inbox\\water_ocean_mb.rdc
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_find_clouds.py

What it does:
  1. Finds every draw whose pixel shader reads a texture named like a cloud input
     (inCloudTexture, inCylCloudTexture, inPotentialTexture, inLowEnergyTexture, g_CloudTexture)
     and prints its shader hashes, source names, bound textures and cbuffer rows.
  2. For each such texture, lists every event that writes it (GetUsage) and, for the writers,
     their shaders, inputs and cbuffers; one level further up for the writers' own inputs.
  3. Prints simple statistics of the small generated textures (mean, coverage) and saves
     every cloud texture as PNG + the writer shaders' disassembly into analysis/raw/
     (gitignored: these can be game assets, never commit them).

Writes analysis/frames/rdc_clouds_<capture>.txt, prints DONE_CLOUDS.
"""

from __future__ import annotations

import os
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_clouds_%s.txt" % NAME)
RAW = os.path.join(ROOT, "analysis", "raw")

CLOUD_NAMES = ("inCloudTexture", "inCylCloudTexture", "inPotentialTexture", "inLowEnergyTexture",
               "g_CloudTexture")
CB_ROWS = 16
MAX_WRITERS = 12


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


def tex_str(t):
    try:
        fmt = t.format.Name()
    except Exception:
        fmt = str(t.format)
    return "%ux%ux%u a%u m%u %s" % (t.width, t.height, getattr(t, "depth", 1), t.arraysize, t.mips, fmt)


class Ctx:
    def __init__(self, c, rd, fh):
        self.c, self.rd, self.fh = c, rd, fh
        self.textures = {int(t.resourceId): t for t in c.GetTextures()}
        self.buffers = {int(b.resourceId): b for b in c.GetBuffers()}
        self.names = {}
        acts = []
        flatten(c.GetRootActions(), acts)
        sf = c.GetStructuredFile()
        for a in acts:
            self.names[a.eventId] = a.GetName(sf)
        self.acts = sorted(acts, key=lambda a: a.eventId)
        self.dumped_asm = set()

    def log(self, s=""):
        self.fh.write(s + "\n")
        self.fh.flush()

    def stage_info(self, pipe, stage):
        refl = pipe.GetShaderReflection(stage)
        if refl is None:
            return None
        raw = bytes(refl.rawBytes)
        src = ""
        try:
            files = refl.debugInfo.files
            if len(files):
                src = os.path.basename(files[0].filename)
        except Exception:
            pass
        return {"refl": refl, "hash": fnv1a64(raw), "entry": pipe.GetShaderEntryPoint(stage), "src": src}

    def srvs(self, stage_mask):
        """(logical name, resource id) of every texture / buffer bound to the stage (used only)."""
        rd, c = self.rd, self.c
        out = []
        d = c.GetD3D11PipelineState()
        r = rd.DescriptorRange()
        r.offset = 0
        r.count = d.descriptorCount
        r.descriptorSize = d.descriptorByteSize
        locs = c.GetDescriptorLocations(d.descriptorStore, [r])
        descs = c.GetDescriptors(d.descriptorStore, [r])
        for lo, de in zip(locs, descs):
            if not (int(lo.stageMask) & int(stage_mask)):
                continue
            rid = int(de.resource)
            if rid == 0:
                continue
            out.append((lo.logicalBindName, rid))
        return out

    def refl_names(self, refl):
        m = {}
        for r in refl.readOnlyResources:
            m["t%s" % getattr(r, "fixedBindNumber", "?")] = r.name
        for r in refl.readWriteResources:
            m["u%s" % getattr(r, "fixedBindNumber", "?")] = r.name
        return m

    def cb_rows(self, pipe, stage, refl, label):
        c = self.c
        for i, cb in enumerate(refl.constantBlocks):
            try:
                bind = pipe.GetConstantBlock(stage, i, 0).descriptor
                data = bytes(c.GetBufferData(bind.resource, bind.byteOffset, min(cb.byteSize, CB_ROWS * 16)))
            except Exception as e:
                self.log("    %s cb %s: %s" % (label, cb.name, e))
                continue
            import struct
            n = len(data) // 16
            self.log("    %s cb%s '%s' size=%d" % (label, getattr(cb, "fixedBindNumber", i), cb.name, cb.byteSize))
            for k in range(n):
                v = struct.unpack_from("<4f", data, k * 16)
                self.log("      [%2d] %s" % (k, "  ".join("%.6g" % x for x in v)))

    def describe(self, eid, depth_label=""):
        rd, c = self.rd, self.c
        c.SetFrameEvent(eid, True)
        pipe = c.GetPipelineState()
        is_cs = "Dispatch" in self.names.get(eid, "")
        self.log("%s--- EID %d  %s" % (depth_label, eid, self.names.get(eid, "")[:100]))
        stages = ((rd.ShaderStage.Compute, "CS", rd.ShaderStageMask.Compute),) if is_cs else (
            (rd.ShaderStage.Vertex, "VS", rd.ShaderStageMask.Vertex),
            (rd.ShaderStage.Pixel, "PS", rd.ShaderStageMask.Pixel))
        bound = []
        for stage, label, mask in stages:
            info = self.stage_info(pipe, stage)
            if info is None:
                continue
            self.log("    %s %016x entry=%s src=%s" % (label, info["hash"], info["entry"], info["src"]))
            names = self.refl_names(info["refl"])
            for slot, rid in self.srvs(mask):
                t = self.textures.get(rid)
                desc = tex_str(t) if t else ("buffer %d B" % self.buffers[rid].length if rid in self.buffers else "?")
                self.log("    %s %-4s %-24s res=%d %s" % (label, slot, names.get(slot, ""), rid, desc))
                bound.append((label, slot, names.get(slot, ""), rid))
            self.cb_rows(pipe, stage, info["refl"], label)
            if label in ("PS", "CS") and info["hash"] not in self.dumped_asm:
                self.dump_asm(eid, pipe, stage, info, label)
        if not is_cs:
            outs = [int(o) for o in self.acts_by_eid(eid).outputs if int(o)]
            for o in outs:
                t = self.textures.get(o)
                self.log("    OUT res=%d %s" % (o, tex_str(t) if t else "?"))
            try:
                d3d = c.GetD3D11PipelineState()
                bs = d3d.outputMerger.blendState.blends[0]
                self.log("    blend en=%s %s/%s  depth func=%s write=%s" % (
                    bs.enabled, bs.colorBlend.source, bs.colorBlend.destination,
                    d3d.outputMerger.depthStencilState.depthFunction,
                    d3d.outputMerger.depthStencilState.depthWrites))
            except Exception:
                pass
        return bound

    def acts_by_eid(self, eid):
        for a in self.acts:
            if a.eventId == eid:
                return a
        return None

    def dump_asm(self, eid, pipe, stage, info, label):
        self.dumped_asm.add(info["hash"])
        path = os.path.join(RAW, "asm_clouds_%s_%016x.txt" % (NAME, info["hash"]))
        try:
            targets = self.c.GetDisassemblyTargets(True)
            tgt = targets[0]
            for t in targets:
                if "DXBC" in t or "asm" in t.lower():
                    tgt = t
                    break
            pso = pipe.GetComputePipelineObject() if label == "CS" else pipe.GetGraphicsPipelineObject()
            with open(path, "w", encoding="utf-8") as f:
                f.write("EID %d %s %016x entry=%s src=%s\n" % (eid, label, info["hash"], info["entry"], info["src"]))
                for cb in info["refl"].constantBlocks:
                    f.write("cb %s size=%d\n" % (cb.name, cb.byteSize))
                    for v in cb.variables:
                        f.write("  +%d %s\n" % (v.byteOffset, v.name))
                f.write(self.c.DisassembleShader(pso, info["refl"], tgt))
            self.log("    asm -> %s" % os.path.relpath(path, ROOT))
        except Exception as e:
            self.log("    asm failed: %s" % e)

    def writers(self, rid):
        out = []
        for u in self.c.GetUsage(self.rid_obj(rid)):
            s = str(u.usage).replace("ResourceUsage.", "")
            if any(k in s for k in ("Target", "RW", "CopyDst", "Clear", "ResolveDst", "GenMips", "CPUWrite")):
                out.append((u.eventId, s))
        return out

    def readers(self, rid):
        out = []
        for u in self.c.GetUsage(self.rid_obj(rid)):
            s = str(u.usage).replace("ResourceUsage.", "")
            if "Resource" in s and "RW" not in s:
                out.append((u.eventId, s))
        return out

    def rid_obj(self, rid):
        t = self.textures.get(rid)
        if t is not None:
            return t.resourceId
        return self.buffers[rid].resourceId

    def tex_stats_and_png(self, rid, tag):
        rd, c = self.rd, self.c
        t = self.textures.get(rid)
        if t is None:
            return
        try:
            fmt = t.format.Name()
            if t.width * t.height <= 1024 * 1024 and ("A8" in fmt or "R8_" in fmt):
                data = bytes(c.GetTextureData(t.resourceId, rd.Subresource(0, 0, 0)))
                n = len(data)
                mean = sum(data) / n / 255.0
                cov = sum(1 for b in data if b > 25) / n
                hist = [0] * 8
                for b in data:
                    hist[b >> 5] += 1
                self.log("    stats res=%d %s mean=%.3f >0.1=%.3f hist8=%s" % (
                    rid, fmt, mean, cov, " ".join("%.3f" % (h / n) for h in hist)))
            ts = rd.TextureSave()
            ts.resourceId = t.resourceId
            ts.destType = rd.FileType.PNG
            ts.mip = 0
            ts.alpha = rd.AlphaMapping.Preserve
            path = os.path.join(RAW, "clouds_%s_%s_res%d.png" % (NAME, tag, rid))
            if "A8" in fmt:
                ts.channelExtract = 3
            c.SaveTexture(ts, path)
            self.log("    png -> %s" % os.path.relpath(path, ROOT))
        except Exception as e:
            self.log("    stats/png failed res=%d: %s" % (rid, e))


def progress(msg):
    with open(OUT + ".progress", "a", encoding="utf-8") as f:
        f.write(msg + "\n")


def run():
    import renderdoc as rd

    os.makedirs(RAW, exist_ok=True)
    progress("start")
    cap = rd.OpenCaptureFile()
    if cap.OpenFile(RDC, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot open " + RDC)
    progress("file open")
    status, c = cap.OpenCapture(rd.ReplayOptions(), None)
    if status != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot replay")
    progress("replay open")
    fh = open(OUT, "w", encoding="utf-8")
    x = Ctx(c, rd, fh)
    x.log("rdc_find_clouds capture=%s" % RDC)

    # 1. Draws that read a cloud-named texture. Checking reflection names needs SetFrameEvent per draw,
    #    so first narrow to draws whose PS binds a 512x512 / 2048-wide / A8 / BC texture... simpler: all draws.
    draw_flag = int(rd.ActionFlags.Drawcall)
    draws = [a for a in x.acts if int(a.flags) & draw_flag]
    x.log("draws=%d" % len(draws))
    hits = []
    seen_ps = {}
    for k, a in enumerate(draws):
        if k % 500 == 0:
            progress("draw %d / %d" % (k, len(draws)))
        c.SetFrameEvent(a.eventId, False)
        pipe = c.GetPipelineState()
        refl = pipe.GetShaderReflection(rd.ShaderStage.Pixel)
        if refl is None:
            continue
        key = int(pipe.GetShader(rd.ShaderStage.Pixel))
        if key not in seen_ps:
            seen_ps[key] = [r.name for r in refl.readOnlyResources if r.name in CLOUD_NAMES]
        if seen_ps[key]:
            hits.append(a.eventId)
    x.log("cloud-reading draws: %s" % hits)

    cloud_tex = {}
    for eid in hits:
        x.log()
        for label, slot, name, rid in x.describe(eid):
            if name in CLOUD_NAMES:
                cloud_tex.setdefault(rid, (name, eid))

    # 2. Who writes each cloud texture.
    done = set()
    for rid, (name, eid) in cloud_tex.items():
        x.log()
        x.log("===== texture %s res=%d %s (read at EID %d)" % (
            name, rid, tex_str(x.textures[rid]) if rid in x.textures else "?", eid))
        x.tex_stats_and_png(rid, name)
        ws = x.writers(rid)
        rs = x.readers(rid)
        x.log("    writers: %s" % ", ".join("%d:%s" % w for w in ws[:40]))
        x.log("    readers: %s" % ", ".join("%d:%s" % r for r in rs[:40]))
        for weid, kind in ws[:MAX_WRITERS]:
            if weid == 0 or "CPUWrite" in kind:
                x.log("    (uploaded by the CPU: a loaded asset or a CPU-made texture, no GPU writer)")
                continue
            if weid in done or "Clear" in kind or "CopyDst" in kind:
                if "CopyDst" in kind:
                    x.log("    (copy at %d: %s)" % (weid, x.names.get(weid, "")[:100]))
                continue
            done.add(weid)
            x.log()
            bound = x.describe(weid, "  ")
            # one level up: writers of the writer's inputs (skip big shared buffers)
            for label, slot, nm, r2 in bound:
                t2 = x.textures.get(r2)
                if t2 is None or t2.width > 1024:
                    continue
                w2 = [w for w in x.writers(r2) if w[0] < weid]
                x.log("      input %s %s res=%d %s writers before: %s" % (
                    slot, nm, r2, tex_str(t2), ", ".join("%d:%s" % w for w in w2[-6:])))
                if r2 not in cloud_tex and t2.width * t2.height <= 1024 * 1024:
                    x.tex_stats_and_png(r2, "in_%s" % (nm or slot))
    x.log()
    x.log("DONE_CLOUDS")
    fh.close()
    c.Shutdown()
    cap.Shutdown()
    print("DONE_CLOUDS")


try:
    run()
except Exception:
    traceback.print_exc()
    with open(OUT, "a", encoding="utf-8") as f:
        f.write(traceback.format_exc())
    print("FAILED_CLOUDS")
if os.environ.get("MGSVCS_RDC_QUIT"):
    os._exit(0)
