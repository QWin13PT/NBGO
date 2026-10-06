"""Print the pixel-shader constant buffers, samplers and SRVs bound at given events (resource ids, offsets,
sampler compare mode), plus the first floats of each constant buffer, to compare bindings between draws.

Usage:
  set MGSVCS_RDC=captures\\inbox\\water_ocean_mb.rdc
  set MGSVCS_EIDS=22534,22939
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_bindings_at.py
Writes analysis/frames/rdc_bindings_<capture>.txt and prints DONE_BINDINGS.
"""

from __future__ import annotations

import os
import struct
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_bindings_%s.txt" % NAME)
EIDS = [int(e) for e in os.environ.get("MGSVCS_EIDS", "").split(",") if e.strip()]


def main():
    import renderdoc as rd

    cap = rd.OpenCaptureFile()
    if cap.OpenFile(RDC, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot open " + RDC)
    status, c = cap.OpenCapture(rd.ReplayOptions(), None)
    if status != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot replay")
    out = open(OUT, "w", encoding="utf-8")
    for eid in EIDS:
        c.SetFrameEvent(eid, True)
        d3d = c.GetD3D11PipelineState()
        ps = d3d.pixelShader
        out.write("=== EID %d\n" % eid)
        for i, cb in enumerate(ps.constantBuffers):
            if int(cb.resourceId) == 0:
                continue
            data = c.GetBufferData(cb.resourceId, cb.vecOffset * 16, 48 * 16)
            n = len(data) // 4
            f = struct.unpack("%df" % n, data[: n * 4])
            row8 = f[32:36] if n >= 36 else ()
            out.write("CB b%d res %d off %d count %d  [8]=%s\n" % (i, int(cb.resourceId), cb.vecOffset, cb.vecCount,
                                                                   " ".join("%.5g" % x for x in row8)))
        for i, s in enumerate(ps.samplers):
            if int(s.resourceId) == 0:
                continue
            out.write("SMP s%d res %d filter %s cmp %s\n" % (i, int(s.resourceId), str(s.filter.filter), str(s.compareFunction)))
        for i, v in enumerate(ps.srvs):
            if int(v.resourceResourceId) == 0:
                continue
            out.write("SRV t%d res %d\n" % (i, int(v.resourceResourceId)))
    out.close()
    print("DONE_BINDINGS")


try:
    main()
except Exception:
    traceback.print_exc()
    with open(OUT, "a", encoding="utf-8") as f:
        f.write(traceback.format_exc())
    print("FAILED_BINDINGS")
if os.environ.get("MGSVCS_RDC_QUIT"):
    os._exit(0)
