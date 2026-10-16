"""Offline visual test: swap our HLSL into a RenderDoc capture and save the frame.

The agent cannot see the game; this replays a capture with one of Fox's shaders
replaced by ours and writes PNGs (before / after) so the result can be inspected.
Resources our plugin adds at runtime (scene copy, FFT textures, our cbuffer) do
not exist in the capture: shaders must have a fallback path for unbound inputs.

Usage (close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\water_ocean_mb.rdc
  set MGSVCS_REPLACE=a0f7776719426909:src\\shaders\\replacements\\a0f7776719426909-ps_replace.hlsl;...
  set MGSVCS_VIEW_EID=24030            (event whose colour target is saved)
  set MGSVCS_DEFINES=MGSVCS_WATER_OFFLINE=1
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_replace_test.py

Writes captures/results/replace_<capture>_<eid>_{fox,ours}.png and
analysis/raw/replace_<capture>.log (compile errors). Prints DONE_REPLACE_TEST.
"""

from __future__ import annotations

import os
import re
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
VIEW_EID = int(os.environ.get("MGSVCS_VIEW_EID", "0") or 0)
DEFINES = [d for d in os.environ.get("MGSVCS_DEFINES", "").split(";") if d.strip()]
OUTDIR = os.path.join(ROOT, "captures", "results")
LOG = os.path.join(ROOT, "analysis", "raw", "replace_%s.log" % NAME)
TAG = os.environ.get("MGSVCS_TAG", "")


def fnv1a64(data):
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def inline_includes(path, seen=None):
    seen = seen or set()
    path = os.path.normpath(path)
    if path in seen:
        return ""
    seen.add(path)
    out = []
    base = os.path.dirname(path)
    for line in open(path, encoding="utf-8").read().splitlines():
        m = re.match(r'\s*#include\s+"([^"]+)"', line)
        if m:
            inc = os.path.join(base, m.group(1))
            if not os.path.isfile(inc):
                inc = os.path.join(ROOT, "src", "shaders", "common", os.path.basename(m.group(1)))
            out.append(inline_includes(inc, seen))
        else:
            out.append(line)
    return "\n".join(out)


def parse_replacements():
    out = []
    for item in os.environ.get("MGSVCS_REPLACE", "").split(";"):
        if ":" not in item:
            continue
        h, path = item.split(":", 1)
        out.append((int(h, 16), os.path.join(ROOT, path)))
    return out


def flatten(actions, out):
    for a in actions:
        out.append(a)
        if a.children:
            flatten(a.children, out)


def save_rt(controller, rd, eid, path, log):
    """The first output target at `eid`; with MGSVCS_ALL_TARGETS=1 every bound one (path_rt<i>.png, alpha kept)."""
    controller.SetFrameEvent(eid, True)
    pipe = controller.GetPipelineState()
    outs = pipe.GetOutputTargets()
    every = os.environ.get("MGSVCS_ALL_TARGETS") == "1"
    saved = 0
    for i, o in enumerate(outs):
        r = getattr(o, "resource", None) or getattr(o, "resourceId", None)
        if r is None or int(r) == 0:
            continue
        ts = rd.TextureSave()
        ts.resourceId = r
        ts.destType = rd.FileType.PNG
        ts.alpha = rd.AlphaMapping.Preserve if every else rd.AlphaMapping.Discard
        ts.mip = 0
        ts.slice.sliceIndex = 0
        p = path[:-4] + "_rt%d.png" % i if every else path
        ok = controller.SaveTexture(ts, p)
        log.write("saved %s ok=%s\n" % (p, ok))
        saved += 1
        if not every:
            break
    if saved == 0:
        log.write("no output target at EID %d\n" % eid)


def run(controller):
    import renderdoc as rd
    os.makedirs(OUTDIR, exist_ok=True)
    os.makedirs(os.path.dirname(LOG), exist_ok=True)
    log = open(LOG, "w", encoding="utf-8")
    try:
        reps = parse_replacements()
        acts = []
        flatten(controller.GetRootActions(), acts)
        draws = [a for a in acts if int(a.flags) & int(rd.ActionFlags.Drawcall)]
        stage_of = {"ps": rd.ShaderStage.Pixel, "vs": rd.ShaderStage.Vertex}
        found = {}
        for a in draws:
            if len(found) == len(reps):
                break
            controller.SetFrameEvent(a.eventId, False)
            pipe = controller.GetPipelineState()
            for st in (rd.ShaderStage.Pixel, rd.ShaderStage.Vertex):
                refl = pipe.GetShaderReflection(st)
                if refl is None:
                    continue
                h = fnv1a64(bytes(refl.rawBytes))
                for rh, path in reps:
                    if rh == h and rh not in found:
                        found[rh] = (pipe.GetShader(st), st, path, a.eventId)
        for pe in [int(x) for x in os.environ.get("MGSVCS_PRE_EIDS", "").split(",") if x.strip()]:
            save_rt(controller, rd, pe, os.path.join(OUTDIR, "replace_%s_%d_pre.png" % (NAME, pe)), log)
        save_rt(controller, rd, VIEW_EID, os.path.join(OUTDIR, "replace_%s_%d_fox%s.png" % (NAME, VIEW_EID, TAG)), log)
        flags = rd.ShaderCompileFlags()
        for rh, (orig, st, path, eid) in found.items():
            src = inline_includes(path)
            src = "".join("#define %s %s\n" % tuple((d.split("=", 1) + ["1"])[:2]) for d in DEFINES) + src
            target = "ps_5_0" if st == rd.ShaderStage.Pixel else "vs_5_0"
            newid, errs = controller.BuildTargetShader("main", rd.ShaderEncoding.HLSL, src.encode("utf-8"), flags, st)
            log.write("build %016x (first EID %d) -> %s\n%s\n" % (rh, eid, newid, errs))
            if int(newid) != 0:
                controller.ReplaceResource(orig, newid)
        missing = [("%016x" % h) for h, _ in reps if h not in found]
        if missing:
            log.write("not found in capture: %s\n" % missing)
        save_rt(controller, rd, VIEW_EID, os.path.join(OUTDIR, "replace_%s_%d_ours%s.png" % (NAME, VIEW_EID, TAG)), log)
    except Exception:
        traceback.print_exc(file=log)
    log.write("DONE_REPLACE_TEST\n")
    log.close()
    print("DONE_REPLACE_TEST")


if "pyrenderdoc" in globals():
    if not pyrenderdoc.IsCaptureLoaded():
        import renderdoc as rd
        pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)
    pyrenderdoc.Replay().BlockInvoke(run)
    if os.environ.get("MGSVCS_RDC_QUIT"):
        os._exit(0)
