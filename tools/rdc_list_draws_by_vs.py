"""List every draw whose vertex shader matches MGSVCS_VS (fnv1a64 hex, comma-separated): EID, index / vertex count,
instance count, indexed or not, vertex layout. For picking draws to export (grass bending, ADR-0051).

  set MGSVCS_RDC=captures\\inbox\\materials-frame3483.rdc
  set MGSVCS_VS=1bd79dceb3e4db32
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_list_draws_by_vs.py
Writes analysis/frames/rdc_draws_vs_<capture>.txt
"""

from __future__ import annotations

import os
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_draws_vs_%s.txt" % NAME)
WANT = {int(x, 16) for x in os.environ.get("MGSVCS_VS", "").split(",") if x.strip()}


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


def run(c):
    import renderdoc as rd
    fh = open(OUT, "w")
    fh.write("capture %s, VS %s\n" % (RDC, ", ".join("%016x" % w for w in sorted(WANT))))
    acts = []
    flatten(c.GetRootActions(), acts)
    acts.sort(key=lambda a: a.eventId)
    cache = {}
    n = 0
    for a in acts:
        if not (int(a.flags) & int(rd.ActionFlags.Drawcall)):
            continue
        c.SetFrameEvent(a.eventId, False)
        pipe = c.GetPipelineState()
        key = int(pipe.GetShader(rd.ShaderStage.Vertex))
        if key not in cache:
            refl = pipe.GetShaderReflection(rd.ShaderStage.Vertex)
            raw = bytes(getattr(refl, "rawBytes", b"") or b"") if refl else b""
            cache[key] = fnv1a64(raw) if raw else None
        if cache[key] not in WANT:
            continue
        n += 1
        layout = ""
        try:
            layout = " ".join("%s%d:%s@%d%s" % (i.name, i.semanticIndex, i.format.Name(), i.byteOffset,
                                               "/inst" if i.perInstance else "") for i in pipe.GetVertexInputs())
        except Exception as e:
            layout = "?" + str(e)[:40]
        fh.write("EID %d VS %016x count %d instances %d indexed %d  %s\n" % (
            a.eventId, cache[key], a.numIndices, a.numInstances, int(bool(int(a.flags) & int(rd.ActionFlags.Indexed))), layout))
    fh.write("%d draws\nDONE\n" % n)
    fh.close()


if "pyrenderdoc" in globals():
    import renderdoc as rd
    if not pyrenderdoc.IsCaptureLoaded():
        pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)

    def _ui(c):
        try:
            run(c)
        except Exception:
            with open(OUT, "a") as f:
                traceback.print_exc(file=f)
    pyrenderdoc.Replay().BlockInvoke(_ui)
    if os.environ.get("MGSVCS_RDC_QUIT"):
        os._exit(0)
