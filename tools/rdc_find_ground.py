"""Ground recon for footprints (contact map): the pass timeline up to the lighting combine.

Answers, per capture: which passes write the G-buffer, which pixel shaders draw the terrain, whether
Fox draws ground decals (footprints, tyre tracks: blended draws into G-buffer targets), and where the
object-velocity pass and the sun pass sit relative to them. Shader names are read from the DXBC
(Fox leaves the source file name in the bytecode, e.g. NewTerrain_Depth_vs.hlsl).

Headless (close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\materials-frame3483.rdc
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_find_ground.py

Writes analysis/frames/rdc_ground_<capture>.txt (hashes, names, formats, counts only; no pixels).
"""

from __future__ import annotations

import os
import re
import sys
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else (
    _env or os.path.join(ROOT, "captures", "inbox", "materials-frame3483.rdc")
)
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_ground_%s.txt" % NAME)

COMBINE_PS = {0xB94D5406D4AFC98B, 0xD7138B85DE8A18B7, 0xECC2ED5838132F1A}
TERRAIN_VS = {0xD5C49820E663FD0E: "terrain depth", 0x71A334CC21C89253: "terrain base", 0x63E7F14D2EE6A980: "terrain base"}
VELOCITY_VS = {0xE2ECDCA3AD9FBCDA: "object velocity", 0x54E130FD: "object velocity"}   # second is a prefix match below
VELOCITY_PS = {0x6C3754E98C3381C0: "camera velocity (fullscreen)"}
NAME_RE = re.compile(rb"[A-Za-z0-9_]{3,80}_(?:ps|vs)(?:\.hlsl)?(?![A-Za-z0-9_])")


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
    try:
        key = (int(stage), int(pipe.GetShader(stage)))
    except Exception:
        key = None
    if key is not None and key in _SHADER_CACHE:
        return _SHADER_CACHE[key]
    out = (None, "")
    try:
        refl = pipe.GetShaderReflection(stage)
    except Exception:
        refl = None
    if refl is not None:
        raw = bytes(getattr(refl, "rawBytes", b"") or b"")
        if raw:
            # prefer the source file name (".hlsl"), else the shortest "<Name>_ps" token: the long matches
            # are Fox's concatenated function-name strings, not the shader's name
            names = NAME_RE.findall(raw)
            files = [n for n in names if n.endswith(b".hlsl")]
            pick = files or names
            nm = min(pick, key=len).decode("ascii", "replace") if pick else ""
            out = (fnv1a64(raw), nm)
    if key is not None:
        _SHADER_CACHE[key] = out
    return out


def tag(vs_h, ps_h, ps_name):
    if vs_h in TERRAIN_VS:
        return TERRAIN_VS[vs_h]
    if vs_h is not None and (vs_h in VELOCITY_VS or (vs_h >> 32) == 0x54E130FD):
        return "object velocity"
    if ps_h in VELOCITY_PS:
        return VELOCITY_PS[ps_h]
    if ps_h in COMBINE_PS:
        return "COMBINE"
    n = ps_name.lower()
    for key, label in (("sunlight", "sun light"), ("footprint", "FOOTPRINT"), ("decal", "DECAL"),
                       ("terrain", "terrain"), ("ssao", "ao"), ("ambient", "ambient")):
        if key in n:
            return label
    return ""


def scan(controller):
    import renderdoc as rd

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    fh = open(OUT, "w", encoding="utf-8")
    log("rdc_find_ground capture=%s" % RDC, fh)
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

    def fmt(r):
        t = textures.get(r)
        return "%d:%dx%d:%s" % (r, t.width, t.height, t.format.Name()) if t else "%d:?" % r

    # Timeline: consecutive draws with the same (render targets, depth) form one "pass".
    passes = []
    cur = None
    for a in draws:
        controller.SetFrameEvent(a.eventId, False)
        pipe = controller.GetPipelineState()
        vs_h, vs_name = shader(pipe, rd.ShaderStage.Vertex)
        ps_h, ps_name = shader(pipe, rd.ShaderStage.Pixel)
        outs = tuple(rid_int(o) for o in a.outputs if rid_int(o))
        depth = rid_int(getattr(a, "depthOut", None))
        blend = False
        try:
            bl = pipe.GetColorBlends()
            blend = any(b.enabled for b in bl[:max(1, len(outs))])
        except Exception:
            pass
        dwrite = None
        sten = ""
        try:
            om = controller.GetD3D11PipelineState().outputMerger
            dss = om.depthStencilState
            dwrite = bool(dss.depthWrites)
            if dss.stencilEnable:
                ff = dss.frontFace
                sten = "stencil ref=%d rmask=%x wmask=%x func=%s pass=%s" % (
                    ff.reference, ff.compareMask, ff.writeMask, ff.function.name, ff.passOperation.name)
        except Exception as e:
            sten = "stencil?" + str(e)[:40]
        rtfmt = ""
        try:
            rtfmt = ",".join(o.format.Name() for o in pipe.GetOutputTargets()[:len(outs)])
        except Exception:
            pass
        sig = (outs, depth)
        if cur is None or cur["sig"] != sig:
            cur = dict(sig=sig, first=a.eventId, last=a.eventId, n=0, shaders={})
            passes.append(cur)
        cur["last"] = a.eventId
        cur["n"] += 1
        k = (vs_h, ps_h)
        s = cur["shaders"].setdefault(k, dict(n=0, idx=0, vs_name=vs_name, ps_name=ps_name, blend=blend,
                                               dwrite=dwrite, tag=tag(vs_h, ps_h, ps_name), first=a.eventId,
                                               sten=set(), rtfmt=rtfmt))
        s["sten"].add(sten)
        s["n"] += 1
        s["idx"] += getattr(a, "numIndices", 0)
        if blend and "blends" not in s:
            try:
                s["blends"] = " ".join("rt%d:%s%s/%s>%s,m%x" % (i, "on" if b.enabled else "off", "",
                                       b.colorBlend.source.name, b.colorBlend.destination.name, b.writeMask)
                                       for i, b in enumerate(pipe.GetColorBlends()[:max(1, len(outs))]))
            except Exception as e:
                s["blends"] = "?" + str(e)
        if ps_h in COMBINE_PS:
            break

    log("", fh)
    log("=== PASS TIMELINE (consecutive draws with the same targets), up to the combine ===", fh)
    for p in passes:
        outs, depth = p["sig"]
        full = any(textures.get(o) is not None and textures[o].width == full_w for o in outs) or (
            depth in textures and textures[depth].width == full_w)
        log("EID %6d-%6d draws=%5d %s rt=[%s] ds=%s" % (
            p["first"], p["last"], p["n"], "FULL" if full else "    ",
            ", ".join(fmt(o) for o in outs), fmt(depth) if depth else "-"), fh)
        for (vs_h, ps_h), s in sorted(p["shaders"].items(), key=lambda kv: kv[1]["first"]):
            log("    %-16s VS=%016x %-34s PS=%016x %-40s n=%d idx=%d blend=%s zwrite=%s" % (
                s["tag"], vs_h or 0, s["vs_name"][:34], ps_h or 0, s["ps_name"][:40], s["n"], s["idx"],
                int(s["blend"]), s["dwrite"]), fh)
            log("        first EID %d%s" % (s["first"], ("  " + s["blends"]) if "blends" in s else ""), fh)
            log("        views=%s  %s" % (s["rtfmt"], " | ".join(sorted(s["sten"]))), fh)
    log("DONE_FIND_GROUND", fh)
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
