"""List every event that touches a texture (writes and reads), to see who renders into it and when.

The texture is given by its RenderDoc id as rdc_export_draws.py writes it (TEX <id> in scene.txt).
Usage:
  set MGSVCS_RDC=captures\\inbox\\water_ocean_mb.rdc
  set MGSVCS_RES=2105           (e.g. the sun shadow atlas)
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_resource_usage.py
Writes analysis/frames/rdc_usage_<capture>.txt and prints DONE_USAGE.
"""

from __future__ import annotations

import os
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_usage_%s.txt" % NAME)
RES = int(os.environ.get("MGSVCS_RES", "0"))


def main():
    import renderdoc as rd

    cap = rd.OpenCaptureFile()
    if cap.OpenFile(RDC, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot open " + RDC)
    status, c = cap.OpenCapture(rd.ReplayOptions(), None)
    if status != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot replay")
    out = open(OUT, "w", encoding="utf-8")
    rid = None
    for t in c.GetTextures():
        if int(t.resourceId) == RES:
            rid = t.resourceId
    if rid is None:
        raise RuntimeError("no texture %d" % RES)
    out.write("resource %d\n" % RES)
    names = {}

    def walk(actions):
        for a in actions:
            names[a.eventId] = a.GetName(c.GetStructuredFile())
            walk(a.children)

    walk(c.GetRootActions())
    for u in c.GetUsage(rid):
        out.write("EID %6d %-28s %s\n" % (u.eventId, str(u.usage).replace("ResourceUsage.", ""), names.get(u.eventId, "")[:80]))
    out.close()
    print("DONE_USAGE")


try:
    main()
except Exception:
    traceback.print_exc()
    with open(OUT, "a", encoding="utf-8") as f:
        f.write(traceback.format_exc())
    print("FAILED_USAGE")
if os.environ.get("MGSVCS_RDC_QUIT"):
    os._exit(0)
