"""Print what is BOUND to the pixel shader stage at given events (constant buffers with their g_x[8] row,
SRVs, samplers with compare mode), whether or not that event's shader uses it. Compares bindings between draws
(e.g. Fox's far ocean tile, where our grid draws, vs a near tile).

Usage:
  set MGSVCS_RDC=captures\\inbox\\water_ocean_mb.rdc
  set MGSVCS_EIDS=22534,22939
  set MGSVCS_SLOTS=b3,t14,s15        (optional filter by logical bind name)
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
SLOTS = {s.strip() for s in os.environ.get("MGSVCS_SLOTS", "").split(",") if s.strip()}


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
        d = c.GetD3D11PipelineState()
        r = rd.DescriptorRange()
        r.offset = 0
        r.count = d.descriptorCount
        r.descriptorSize = d.descriptorByteSize
        locs = c.GetDescriptorLocations(d.descriptorStore, [r])
        descs = c.GetDescriptors(d.descriptorStore, [r])
        smps = c.GetSamplerDescriptors(d.descriptorStore, [r])
        out.write("=== EID %d\n" % eid)
        for lo, de, sd in zip(locs, descs, smps):
            if not (int(lo.stageMask) & int(rd.ShaderStageMask.Pixel)):
                continue
            name = lo.logicalBindName
            if SLOTS and name not in SLOTS:
                continue
            if lo.category == rd.DescriptorCategory.Sampler:
                if int(getattr(sd, "object", 0)) == 0 and not SLOTS:
                    continue
                out.write("%s cmp=%s filter=%s\n" % (name, str(sd.compareFunction).split(".")[-1],
                                                     str(sd.filter.filter).split(".")[-1]))
                continue
            if int(de.resource) == 0:
                continue
            line = "%s res=%d off=%d" % (name, int(de.resource), de.byteOffset)
            if lo.category == rd.DescriptorCategory.ConstantBlock:
                data = bytes(c.GetBufferData(de.resource, de.byteOffset, 9 * 16))
                if len(data) >= 9 * 16:
                    f = struct.unpack("36f", data[:144])
                    line += " [8]=(%s)" % " ".join("%.5g" % x for x in f[32:36])
            out.write(line + "\n")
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
