"""Print the post-VS vertices (every output float) of a few draws, e.g. a HUD quad's screen corners and UVs.

Usage (close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\car_icon.rdc
  set MGSVCS_EIDS=17810,17821
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_draw_verts.py
Writes analysis/frames/rdc_draw_verts_<capture>.txt.
"""

import os
import struct
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
EIDS = [int(x) for x in os.environ.get("MGSVCS_EIDS", "").split(",") if x.strip()]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_draw_verts_%s.txt" % NAME)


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
        n = 6   # HUD quads
        mesh = c.GetPostVSData(0, 0, rd.MeshDataStage.VSOut)
        stride = mesh.vertexByteStride
        out.write("EID %d: %d indices, post-VS stride %d bytes, %d vertices\n" % (eid, n, stride, mesh.numIndices))
        cnt = max(mesh.numIndices, n)
        raw = bytes(c.GetBufferData(mesh.vertexResourceId, mesh.vertexByteOffset, stride * cnt))
        for k in range(cnt):
            if (k + 1) * stride > len(raw):
                break
            vals = struct.unpack_from("<%df" % (stride // 4), raw, k * stride)
            out.write("  v%d: %s\n" % (k, " ".join("%.4f" % v for v in vals)))
        # constant buffers of the pixel / vertex shader: first 16 floats each (UV transforms often live there)
        d = c.GetD3D11PipelineState()
        for stage, sh in (("VS", d.vertexShader), ("PS", d.pixelShader)):
            out.write("  %s %s\n" % (stage, sh.resourceId))
    out.write("DONE\n")
    out.close()
    c.Shutdown()
    cap.Shutdown()


try:
    main()
except Exception:
    with open(OUT, "a", encoding="utf-8") as f:
        f.write(traceback.format_exc())
if os.environ.get("MGSVCS_RDC_QUIT"):
    os._exit(0)
