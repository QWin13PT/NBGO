"""Post-chain recon (film look, ADR pending): Fox's grade inputs and every draw after the grade.

Usage (close other qrenderdoc first; one capture at a time):
  set MGSVCS_RDC=captures\\inbox\\sky_sun_clear_day.rdc
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_find_post.py

What it does:
  1. Finds the colour-grade draw (PS reads both inColorLUT and inBloom = Fox Tonemap_ps family)
     and the FILTERLUT pack draw before it (PS reads inBaseLut0).
  2. Saves the grade's inputs and output as raw texel bytes + PNG into analysis/raw/
     (gitignored: frames and LUTs are game data, never commit them):
       post_<cap>_image.bin     grade inImage (8-bit, alpha = sqrt(L/32) HDR luminance where written)
       post_<cap>_bloom.bin     inBloom (quarter res)
       post_<cap>_lutstrip.bin  inColorLUT 256x16 strip
       post_<cap>_lut3d.bin     inBaseLut0 16x16x16 volume (all slices)
       post_<cap>_graded.bin    grade output
     Width / height / format of each go in the text log.
  3. Lists every draw after the grade (grouped runs of the same PS) with shader hash, source name,
     inputs, outputs and blend: where AA, the HUD, the damage overlay and the final blit sit.

Writes analysis/frames/rdc_post_<capture>.txt, prints DONE_POST.
"""

from __future__ import annotations

import os
import struct
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_post_%s.txt" % NAME)
RAW = os.path.join(ROOT, "analysis", "raw")
CB_ROWS = 12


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


def progress(msg):
    with open(OUT + ".progress", "a", encoding="utf-8") as f:
        f.write(msg + "\n")


class Ctx:
    def __init__(self, c, rd, fh):
        self.c, self.rd, self.fh = c, rd, fh
        self.textures = {int(t.resourceId): t for t in c.GetTextures()}
        acts = []
        flatten(c.GetRootActions(), acts)
        sf = c.GetStructuredFile()
        self.names = {a.eventId: a.GetName(sf) for a in acts}
        self.acts = sorted(acts, key=lambda a: a.eventId)
        self.by_eid = {a.eventId: a for a in self.acts}

    def log(self, s=""):
        self.fh.write(s + "\n")
        self.fh.flush()

    def ps_info(self, pipe):
        refl = pipe.GetShaderReflection(self.rd.ShaderStage.Pixel)
        if refl is None:
            return None
        src = ""
        try:
            files = refl.debugInfo.files
            if len(files):
                src = os.path.basename(files[0].filename)
        except Exception:
            pass
        return {"refl": refl, "hash": fnv1a64(bytes(refl.rawBytes)), "src": src}

    def ps_srvs(self):
        rd, c = self.rd, self.c
        d = c.GetD3D11PipelineState()
        r = rd.DescriptorRange()
        r.offset = 0
        r.count = d.descriptorCount
        r.descriptorSize = d.descriptorByteSize
        out = []
        for lo, de in zip(c.GetDescriptorLocations(d.descriptorStore, [r]), c.GetDescriptors(d.descriptorStore, [r])):
            if int(lo.stageMask) & int(rd.ShaderStageMask.Pixel) and int(de.resource):
                out.append((lo.logicalBindName, int(de.resource)))
        return out

    def names_of(self, refl):
        return {"t%s" % getattr(r, "fixedBindNumber", "?"): r.name for r in refl.readOnlyResources}

    def cb_rows(self, pipe, refl):
        for i, cb in enumerate(refl.constantBlocks):
            try:
                bind = pipe.GetConstantBlock(self.rd.ShaderStage.Pixel, i, 0).descriptor
                data = bytes(self.c.GetBufferData(bind.resource, bind.byteOffset, min(cb.byteSize, CB_ROWS * 16)))
            except Exception as e:
                self.log("      cb %s: %s" % (cb.name, e))
                continue
            self.log("      cb%s '%s' size=%d" % (getattr(cb, "fixedBindNumber", i), cb.name, cb.byteSize))
            for k in range(len(data) // 16):
                v = struct.unpack_from("<4f", data, k * 16)
                self.log("        [%2d] %s" % (k, "  ".join("%.6g" % x for x in v)))

    def save(self, rid, tag):
        rd, c = self.rd, self.c
        t = self.textures.get(rid)
        if t is None:
            self.log("    save %s: res %d not a texture" % (tag, rid))
            return
        path = os.path.join(RAW, "post_%s_%s.bin" % (NAME, tag))
        try:
            # For a 3D texture, mip 0 holds every depth slice.
            with open(path, "wb") as f:
                f.write(bytes(c.GetTextureData(t.resourceId, rd.Subresource(0, 0, 0))))
            self.log("    raw %-9s res=%d %s -> %s (%d B)" % (
                tag, rid, tex_str(t), os.path.relpath(path, ROOT), os.path.getsize(path)))
            ts = rd.TextureSave()
            ts.resourceId = t.resourceId
            ts.destType = rd.FileType.PNG
            ts.mip = 0
            ts.alpha = rd.AlphaMapping.Preserve
            c.SaveTexture(ts, path[:-4] + ".png")
            ts.channelExtract = 3
            c.SaveTexture(ts, path[:-4] + "_alpha.png")
        except Exception as e:
            self.log("    save %s failed: %s" % (tag, e))


def run():
    import renderdoc as rd

    os.makedirs(RAW, exist_ok=True)
    progress("start")
    cap = rd.OpenCaptureFile()
    if cap.OpenFile(RDC, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot open " + RDC)
    status, c = cap.OpenCapture(rd.ReplayOptions(), None)
    if status != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot replay")
    progress("replay open")
    fh = open(OUT, "w", encoding="utf-8")
    x = Ctx(c, rd, fh)
    x.log("rdc_find_post capture=%s" % RDC)

    draw_flag = int(rd.ActionFlags.Drawcall) | int(rd.ActionFlags.Dispatch)
    draws = [a for a in x.acts if int(a.flags) & draw_flag]
    x.log("draws+dispatches=%d" % len(draws))

    # Pass 1: per-draw PS hash + resource names (cache reflection per PS object).
    ps_cache = {}
    rows = []
    grade_eid = pack_eid = None
    for k, a in enumerate(draws):
        if k % 1000 == 0:
            progress("scan %d / %d" % (k, len(draws)))
        c.SetFrameEvent(a.eventId, False)
        pipe = c.GetPipelineState()
        key = int(pipe.GetShader(rd.ShaderStage.Pixel))
        if key not in ps_cache:
            info = x.ps_info(pipe)
            ps_cache[key] = None if info is None else (info["hash"], info["src"],
                                                       [r.name for r in info["refl"].readOnlyResources])
        info = ps_cache[key]
        rows.append((a.eventId, info))
        if info is None:
            continue
        res = info[2]
        if "inBaseLut0" in res:
            pack_eid = a.eventId
        if "inColorLUT" in res and "inBloom" in res:
            grade_eid = a.eventId
    x.log("grade EID=%s  FILTERLUT pack EID=%s" % (grade_eid, pack_eid))
    if grade_eid is None:
        raise RuntimeError("grade draw not found")

    # Pass 2: the grade itself, its inputs and output.
    for tag_eid, label in ((pack_eid, "pack"), (grade_eid, "grade")):
        if tag_eid is None:
            continue
        x.log()
        x.log("=== %s EID %d  %s" % (label, tag_eid, x.names.get(tag_eid, "")[:100]))
        c.SetFrameEvent(tag_eid, True)
        pipe = c.GetPipelineState()
        info = x.ps_info(pipe)
        x.log("    PS %016x src=%s" % (info["hash"], info["src"]))
        nm = x.names_of(info["refl"])
        srvs = x.ps_srvs()
        for slot, rid in srvs:
            t = x.textures.get(rid)
            x.log("    %-4s %-16s res=%d %s" % (slot, nm.get(slot, ""), rid, tex_str(t) if t else "?"))
        x.cb_rows(pipe, info["refl"])
        outs = [int(o) for o in x.by_eid[tag_eid].outputs if int(o)]
        for o in outs:
            x.log("    OUT res=%d %s" % (o, tex_str(x.textures[o]) if o in x.textures else "?"))
        if label == "pack":
            for slot, rid in srvs:
                if nm.get(slot) == "inBaseLut0":
                    x.save(rid, "lut3d")
        else:
            for slot, rid in srvs:
                tag = {"inImage": "image", "inBloom": "bloom", "inColorLUT": "lutstrip"}.get(nm.get(slot, ""))
                if tag:
                    x.save(rid, tag)
    # Output right after the grade draw (before FXAA overwrites the same target).
    outs = [int(o) for o in x.by_eid[grade_eid].outputs if int(o)]
    if outs:
        c.SetFrameEvent(grade_eid, True)
        x.save(outs[0], "graded")

    # Pass 3: everything after the grade, grouped by consecutive PS.
    x.log()
    x.log("=== draws after the grade (runs of the same PS grouped)")
    run_start = None
    prev = None
    count = 0
    detail_left = 40

    def flush(start, last, info, n):
        nonlocal detail_left
        h = "%016x" % info[0] if info else "-"
        src = info[1] if info else ""
        x.log("  EID %d..%d  x%d  PS %s  %s  %s" % (start, last, n, h, src, x.names.get(start, "")[:60]))
        if detail_left > 0 and info is not None:
            detail_left -= 1
            c.SetFrameEvent(start, True)
            pipe = c.GetPipelineState()
            pi = x.ps_info(pipe)
            nm = x.names_of(pi["refl"])
            ins = ", ".join("%s %s res=%d %s" % (s, nm.get(s, ""), r, tex_str(x.textures[r]) if r in x.textures else "buf")
                            for s, r in x.ps_srvs())
            x.log("      in: %s" % ins)
            o = [int(v) for v in x.by_eid[start].outputs if int(v)]
            x.log("      out: %s" % ", ".join("res=%d %s" % (v, tex_str(x.textures[v]) if v in x.textures else "?")
                                             for v in o))
            try:
                d3d = c.GetD3D11PipelineState()
                bs = d3d.outputMerger.blendState.blends[0]
                x.log("      blend en=%s %s/%s" % (bs.enabled, bs.colorBlend.source, bs.colorBlend.destination))
            except Exception:
                pass

    last = None
    for eid, info in rows:
        if eid <= grade_eid:
            continue
        h = info[0] if info else None
        if run_start is not None and h == prev:
            count += 1
            last = eid
            continue
        if run_start is not None:
            flush(run_start, last, prev_info, count)
        run_start, prev, prev_info, count, last = eid, h, info, 1, eid
    if run_start is not None:
        flush(run_start, last, prev_info, count)

    x.log()
    x.log("DONE_POST")
    fh.close()
    c.Shutdown()
    cap.Shutdown()
    print("DONE_POST")


try:
    run()
except Exception:
    traceback.print_exc()
    with open(OUT, "a", encoding="utf-8") as f:
        f.write(traceback.format_exc())
    print("FAILED_POST")
if os.environ.get("MGSVCS_RDC_QUIT"):
    os._exit(0)
