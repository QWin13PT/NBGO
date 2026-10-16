"""ADR-0050 gate 0: does the scene alpha still hold the combine's HDR luminance when Fox's cutscene DOF bake reads it?
Also works on gameplay captures (2026-10-16): there the "bake" is DepthOfFieldBlurRatio, and the alpha is read just
before it (that draw overwrites the alpha with the CoC). This is the slot a photo-mode DOF would use.

Usage (close other qrenderdoc first; one capture at a time):
  set MGSVCS_RDC=captures\\inbox\\dof_cut_frame6131.rdc
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_dof_alpha.py

The combine (DR_VolFog_TppTonemap, b94d5406d4afc98b) writes alpha = sqrt(L / 32). DOF_ScatterBakeFirst's ColorDecode reads
it back as a^2 * 32 and expands colour where that is >= 1 (a >= 0.177, 46/255). This script:
  1. reads the scene buffer (the bake's t0) right after the combine;
  2. after every later draw that writes that buffer, counts the pixels whose alpha changed (and by how much), so any
     overwrite is attributed to a pass;
  3. reads it again at the bake and compares with the combine: equal / changed, and the same for the HDR pixels only.
Saves both alphas as PNG to analysis/raw/ (gitignored). Log: analysis/frames/rdc_dofalpha_<capture>.txt.
"""

from __future__ import annotations

import os
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_dofalpha_%s.txt" % NAME)
RAW = os.path.join(ROOT, "analysis", "raw")
HDR_A = 46   # a^2 * 32 >= 1  <=>  a >= 0.1768 = 45.1/255


def flatten(actions, out):
    for a in actions:
        out.append(a)
        flatten(a.children, out)


def run():
    import renderdoc as rd

    cap = rd.OpenCaptureFile()
    if cap.OpenFile(RDC, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot open " + RDC)
    status, c = cap.OpenCapture(rd.ReplayOptions(), None)
    if status != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot replay")
    fh = open(OUT, "w", encoding="utf-8")

    def log(s=""):
        fh.write(s + "\n")
        fh.flush()

    textures = {int(t.resourceId): t for t in c.GetTextures()}
    acts = []
    flatten(c.GetRootActions(), acts)
    acts = sorted(acts, key=lambda a: a.eventId)
    draws = [a for a in acts if int(a.flags) & int(rd.ActionFlags.Drawcall)]
    log("rdc_dof_alpha capture=%s" % RDC)

    def ps_src(pipe):
        refl = pipe.GetShaderReflection(rd.ShaderStage.Pixel)
        if refl is None or not len(refl.debugInfo.files):
            return ""
        return os.path.basename(refl.debugInfo.files[0].filename)

    def outs(pipe):
        return [int(o.resource) for o in pipe.GetOutputTargets() if int(o.resource) != 0]

    # find the bake and its t0, then the last combine before it
    bake = None
    scene = None
    gameplay = False
    srcs = {}
    for a in draws:
        c.SetFrameEvent(a.eventId, False)
        pipe = c.GetPipelineState()
        s = ps_src(pipe)
        srcs[a.eventId] = (s, outs(pipe))
        if "DOF_ScatterBakeFirst" in s:
            bake = a.eventId
            for r in pipe.GetReadOnlyResources(rd.ShaderStage.Pixel):
                if getattr(r.access, "index", -1) == 0:
                    scene = int(r.descriptor.resource)
            break
        if "DepthOfFieldBlurRatio_ps" in s and srcs[a.eventId][1]:
            # gameplay chain: the CoC draw overwrites the scene alpha, so read the alpha just before it
            bake = a.eventId
            scene = srcs[a.eventId][1][0]
            gameplay = True
            break
    if bake is None or scene is None:
        log("no DOF_ScatterBakeFirst / DepthOfFieldBlurRatio draw: this capture has no DOF")
        return finish(log, fh, c, cap)
    combine = None
    for eid, (s, o) in srcs.items():
        if eid < bake and "DR_VolFog_TppTonemap" in s and scene in o:
            combine = eid
    if combine is None:
        log("no combine writing res %d before the bake at EID %d" % (scene, bake))
        return finish(log, fh, c, cap)
    t = textures[scene]
    w, h = t.width, t.height
    log("scene res=%d %dx%d %s; combine EID %d; bake EID %d" % (scene, w, h, t.format.Name(), combine, bake))

    def alpha_at(eid):
        c.SetFrameEvent(eid, True)
        data = bytes(c.GetTextureData(t.resourceId, rd.Subresource(0, 0, 0)))
        return data[3::4]   # BGRA8: alpha is byte 3

    a0 = alpha_at(combine)
    n = len(a0)
    hdr0 = sum(1 for v in a0 if v >= HDR_A)
    hist = [0] * 8
    for v in a0:
        hist[v >> 5] += 1
    log("after combine: alpha min %d max %d mean %.1f; HDR pixels (a >= %d) %d (%.2f%%)"
        % (min(a0), max(a0), sum(a0) / float(n), HDR_A, hdr0, 100.0 * hdr0 / n))
    log("  alpha histogram by 32s: %s" % " ".join(str(x) for x in hist))

    prev = a0
    log("writers between combine and bake (changed alpha px, mean |da| on those, HDR px changed):")
    for eid, (s, o) in srcs.items():
        if combine < eid < bake and scene in o:
            cur = alpha_at(eid)
            if len(cur) != n:
                log("  EID %d %-46s readback size %d, expected %d: skipped" % (eid, s, len(cur), n))
                continue
            ch = 0
            dsum = 0
            hch = 0
            for i in range(0, n):
                if cur[i] != prev[i]:
                    ch += 1
                    dsum += abs(cur[i] - prev[i])
                    if a0[i] >= HDR_A:
                        hch += 1
            if ch:
                log("  EID %d %-46s %9d  %6.1f  %9d" % (eid, s, ch, dsum / float(ch), hch))
            prev = cur
    if gameplay:
        log("gameplay chain: 'bake' = DepthOfFieldBlurRatio EID %d, alpha read just before it" % bake)
    a1 = alpha_at(bake - 1 if gameplay else bake)
    same = sum(1 for i in range(n) if a1[i] == a0[i])
    hdr_same = sum(1 for i in range(n) if a0[i] >= HDR_A and a1[i] == a0[i])
    hdr1 = sum(1 for v in a1 if v >= HDR_A)
    zero1 = sum(1 for v in a1 if v == 0)
    log("at bake: alpha equal to the combine on %d px (%.2f%%); HDR px kept %d of %d; HDR px now %d; alpha 0 on %d px"
        % (same, 100.0 * same / n, hdr_same, hdr0, hdr1, zero1))
    try:
        for tag, eid in (("combine", combine), ("bake", bake)):
            c.SetFrameEvent(eid - 1 if (gameplay and tag == "bake") else eid, True)
            ts = rd.TextureSave()
            ts.resourceId = t.resourceId
            ts.destType = rd.FileType.PNG
            ts.channelExtract = 3
            ts.alpha = rd.AlphaMapping.Discard
            c.SaveTexture(ts, os.path.join(RAW, "dofalpha_%s_%s.png" % (NAME, tag)))
        log("saved analysis/raw/dofalpha_%s_{combine,bake}.png" % NAME)
    except Exception as e:
        log("png save failed: %s" % e)
    finish(log, fh, c, cap)


def finish(log, fh, c, cap):
    log("DONE_DOFALPHA")
    fh.close()
    c.Shutdown()
    cap.Shutdown()
    print("DONE_DOFALPHA")


try:
    run()
except Exception:
    traceback.print_exc()
    with open(OUT, "a", encoding="utf-8") as f:
        f.write(traceback.format_exc())
    print("FAILED_DOFALPHA")
if os.environ.get("MGSVCS_RDC_QUIT"):
    os._exit(0)
