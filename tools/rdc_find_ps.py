"""List the EIDs of draws using given pixel shaders (FNV-1a 64 of the bytecode, as mgsvcs_core.asi).

Usage:
  set MGSVCS_RDC=captures\\inbox\\water_river_afegan.rdc
  set MGSVCS_PS=94ebfbaef8847e35,88bb7688e2536007,b94d5406d4afc98b
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_find_ps.py
Writes analysis/frames/rdc_ps_<capture>.txt (or MGSVCS_OUT, so a new search does not overwrite a tracked
listing) and prints DONE_FIND_PS.
"""

from __future__ import annotations

import os
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.environ.get("MGSVCS_OUT") or os.path.join(ROOT, "analysis", "frames", "rdc_ps_%s.txt" % NAME)
WANT = {int(h, 16) for h in os.environ.get("MGSVCS_PS", "").split(",") if h.strip()}


def fnv1a64(data):
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def main():
    import renderdoc as rd

    cap = rd.OpenCaptureFile()
    if cap.OpenFile(RDC, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot open " + RDC)
    status, c = cap.OpenCapture(rd.ReplayOptions(), None)
    if status != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot replay")
    out = open(OUT, "w", encoding="utf-8")
    draws = []

    def walk(actions):
        for a in actions:
            if a.flags & rd.ActionFlags.Drawcall:
                draws.append(a)
            walk(a.children)

    walk(c.GetRootActions())
    seen = {}
    for a in draws:
        c.SetFrameEvent(a.eventId, False)
        refl = c.GetPipelineState().GetShaderReflection(rd.ShaderStage.Pixel)
        if refl is None:
            continue
        rid = refl.resourceId
        if rid not in seen:
            seen[rid] = fnv1a64(bytes(refl.rawBytes))
        if seen[rid] in WANT:
            line = "EID %d PS=%016x indices=%d" % (a.eventId, seen[rid], a.numIndices)
            out.write(line + "\n")
            print(line)
    out.write("DONE_FIND_PS\n")
    out.close()
    c.Shutdown()
    cap.Shutdown()


try:
    main()
except Exception:  # noqa: BLE001
    with open(OUT, "a", encoding="utf-8") as f:
        f.write(traceback.format_exc())
if os.environ.get("MGSVCS_RDC_QUIT"):
    os._exit(0)
