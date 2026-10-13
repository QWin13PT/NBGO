"""Print the texels of a small texture bound to a pixel shader slot at one draw (e.g. Fox's 8x8 g_tex_mesh dither).

Usage (close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\water_River_africa.rdc
  set MGSVCS_EID=1568
  set MGSVCS_SLOT=t15          (logical bind name, as rdc_bindings_at.py prints it)
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_dump_small_texture.py
Writes analysis/frames/rdc_small_texture_<capture>_<eid>_<slot>.txt: texel bytes in memory order, only for
textures up to 64x64 (a tiny generated pattern, not a game asset).
"""

import os
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
EID = int(os.environ.get("MGSVCS_EID", "0"))
SLOT = os.environ.get("MGSVCS_SLOT", "t15")
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_small_texture_%s_%d_%s.txt" % (NAME, EID, SLOT))


def main():
    import renderdoc as rd

    cap = rd.OpenCaptureFile()
    if cap.OpenFile(RDC, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot open " + RDC)
    status, c = cap.OpenCapture(rd.ReplayOptions(), None)
    if status != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot replay")
    textures = {int(t.resourceId): t for t in c.GetTextures()}
    out = open(OUT, "w", encoding="utf-8")
    c.SetFrameEvent(EID, True)
    d = c.GetD3D11PipelineState()
    r = rd.DescriptorRange()
    r.offset = 0
    r.count = d.descriptorCount
    r.descriptorSize = d.descriptorByteSize
    locs = c.GetDescriptorLocations(d.descriptorStore, [r])
    descs = c.GetDescriptors(d.descriptorStore, [r])
    for lo, de in zip(locs, descs):
        if not (int(lo.stageMask) & int(rd.ShaderStageMask.Pixel)) or lo.logicalBindName != SLOT:
            continue
        t = textures.get(int(de.resource))
        if t is None or t.width > 64 or t.height > 64:
            out.write("%s: not a small texture\n" % SLOT)
            continue
        data = bytes(c.GetTextureData(de.resource, rd.Subresource(0, 0, 0)))
        bpp = len(data) // (t.width * t.height)
        out.write("EID %d %s res %d %dx%d %s bytes/texel=%d (memory order)\n" % (
            EID, SLOT, int(de.resource), t.width, t.height, t.format.Name(), bpp))
        for y in range(t.height):
            out.write(" ".join("/".join("%3d" % b for b in data[(y * t.width + x) * bpp:(y * t.width + x + 1) * bpp])
                               for x in range(t.width)) + "\n")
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
